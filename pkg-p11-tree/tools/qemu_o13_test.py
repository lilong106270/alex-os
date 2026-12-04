#!/usr/bin/env python3
"""QEMU O13 stage A+B acceptance: window maximize/restore and the
taskbar clock. Files opens at (400,110,560,300); the maximize button
moves it to (4,28,1272,736); a title-bar double-click restores it.
The taskbar's right end must show a full date-time string (its cell
area is far wider than the old "GUI / WM" tag)."""
import os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o13-", dir="/tmp")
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


def type_text(mon, text):
    for ch in text:
        mon.key(key_of(ch))


def load_ppm(path):
    with open(path, "rb") as fh:
        data = fh.read()
    parts = data.split(b"\n", 3)
    return int(parts[1].split()[0]), parts[3]


def px(body, w, x, y):
    o = (y * w + x) * 3
    return (body[o], body[o + 1], body[o + 2])


def zone_ink(body, w, x0, y0, x1, y1, bg):
    n = 0
    for yy in range(y0, y1):
        base = yy * w * 3
        for xx in range(x0, x1):
            o = base + xx * 3
            if (body[o], body[o + 1], body[o + 2]) != bg:
                n += 1
    return n


def main():
    p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg",
        "-cpu", "qemu64", "-m", "512",
        "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
        "-drive", f"if=pflash,format=raw,file={TMP}/vars.fd",
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={TMP}/nvme-data.raw",
        "-device", "nvme,drive=d1,serial=LONGOSO13",
        "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
        "-monitor", f"unix:{SOCK},server=on,wait=off", "-no-reboot"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    mon = Mon(SOCK)
    pos = [640, 400]

    def click(x, y):
        mon.cmd(f"mouse_move {x - pos[0]} {y - pos[1]}", 0.35)
        pos[0], pos[1] = x, y
        mon.cmd("mouse_button 1", 0.3)
        mon.cmd("mouse_button 0", 0.5)

    def click_here():
        mon.cmd("mouse_button 1", 0.15)
        mon.cmd("mouse_button 0", 0.15)

    try:
        check("BOOT_READY", wait_for("[SCHED] preemptive", 180))
        time.sleep(2)
        # taskbar clock: the datetime string's cells cover a wide zone
        mon.cmd(f"screendump {TMP}/desk.ppm", 1.2)
        w, body = load_ppm(f"{TMP}/desk.ppm")
        ink = zone_ink(body, w, 1112, 772, 1272, 798, (20, 31, 40))
        check("CLOCK_ZONE_WIDE", ink > 1800)
        m = len(serial())
        type_text(mon, "gui files\n")
        check("FILES_OPEN", wait_for("[WM] open files", 15, m))
        time.sleep(1)
        m = len(serial())
        click(891, 122)                     # maximize button
        check("MAXIMIZE_LOG", wait_for("[WM] maximize", 10, m))
        time.sleep(1)
        mon.cmd(f"screendump {TMP}/max.ppm", 1.2)
        w, body = load_ppm(f"{TMP}/max.ppm")
        check("MAX_CORNER_CUT", px(body, w, 4, 28) == (16, 24, 32))
        check("MAX_TOP_BORDER", px(body, w, 100, 28) == (0, 200, 200))
        check("MAX_TITLE_FAR", px(body, w, 1100, 40) == (0, 95, 115))
        m = len(serial())
        # title double-click: BOTH presses fast (0.15 s waits). TCG
        # guest ticks dilate ~1.5x vs the host clock; a slow first
        # click alone eats the 150-tick window (measured by trace).
        mon.cmd("mouse_move -291 -82", 0.35)
        pos[0], pos[1] = 600, 40
        mon.cmd("mouse_button 1", 0.15)
        mon.cmd("mouse_button 0", 0.15)
        mon.cmd("mouse_button 1", 0.15)
        mon.cmd("mouse_button 0", 0.3)
        check("RESTORE_LOG", wait_for("[WM] restore", 10, m))
        time.sleep(1)
        mon.cmd(f"screendump {TMP}/restored.ppm", 1.2)
        w, body = load_ppm(f"{TMP}/restored.ppm")
        check("RESTORED_TOP", px(body, w, 600, 110) == (0, 200, 200))
        check("RESTORED_CLEAR", px(body, w, 100, 28) == (16, 24, 32))
        print(f"artifacts: {TMP} (clock ink {ink})")
    finally:
        p.terminate()
        try:
            p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            p.kill()
    ok = all(checks)
    print(f"QEMU O13 TEST: {'PASS' if ok else 'FAIL'} ({sum(checks)}/{len(checks)} checks)")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
