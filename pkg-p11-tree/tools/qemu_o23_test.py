#!/usr/bin/env python3
"""QEMU O23 acceptance: boot authentication.
With no PIN configured the lock stays the O22 visual screen.
Setting a 4-digit PIN in Settings turns it into a real gate:
a wrong PIN is rejected (still locked), the right one unlocks.
After a power cycle the gate is up from boot and shell commands
typed at it go nowhere until the PIN is entered."""
import os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o23-", dir="/tmp")
subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                       "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                       "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
subprocess.check_call(["python3", os.path.join(HERE, "make_nvme_test_disk.py"),
                       "--out", f"{TMP}/nvme-data.raw"], stdout=subprocess.DEVNULL)
LOG = f"{TMP}/serial.log"
checks = []
LOCK_FILL = (0x0a, 0x10, 0x18)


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
            "-device", "nvme,drive=d1,serial=LONGOSO23",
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
    b = Boot("1")
    try:
        check("BOOT1_READY", b.wait_for("[NVMe STORAGE] READY", 180))
        time.sleep(2)
        m = len(b.serial())
        b.type_text("gui settings\n")            # no PIN yet: O22 behavior
        check("UNLOCK_NOPIN", b.wait_for("[WM] unlock", 15, m))
        check("SETTINGS_OPEN", b.wait_for("[WM] open settings", 15, m))
        time.sleep(1)
        m = len(b.serial())
        b.click(528, 468)                        # O26: Security page (O28 sidebar)
        check("SEC_PAGE", b.wait_for("[WM] settings page 8", 15, m))
        m = len(b.serial())
        b.click(700, 460)                        # PIN row on the Security page
        check("PIN_PROMPT", b.wait_for("[WM] pin prompt", 15, m))
        time.sleep(1)
        d = b.shot("pp")
        check("PP_INK", pixel(d, 640, 288) != LOCK_FILL)
        m = len(b.serial())
        b.type_text("1234\n")
        check("PIN_SET", b.wait_for("[WM] pin set", 15, m))
        time.sleep(1)
        b.click(48, 785)                         # launcher
        time.sleep(1)
        m = len(b.serial())
        b.click(239, 736)                        # Lock button
        check("RELOCK", b.wait_for("[WM] lock", 15, m))
        time.sleep(1)
        d = b.shot("gate")
        check("GATE_INK", pixel(d, 300, 300) == LOCK_FILL)
        m = len(b.serial())
        b.type_text("9999\n")                    # wrong PIN
        check("AUTH_FAIL", b.wait_for("[WM] auth fail", 15, m))
        time.sleep(1)
        d = b.shot("still")
        check("STILL_LOCKED", pixel(d, 300, 300) == LOCK_FILL)
        m = len(b.serial())
        b.type_text("1234\n")                    # right PIN
        check("AUTH_OK", b.wait_for("[WM] auth ok", 15, m))
        check("UNLOCKED", b.wait_for("[WM] unlock", 15, m))
        time.sleep(1)
        d = b.shot("in")
        check("DESKTOP_BACK", pixel(d, 300, 300) != LOCK_FILL)
        b.type_text("poweroff\n")
        check("POWEROFF", b.wait_for("[POWER] poweroff via ACPI S5", 30))
        time.sleep(3)
    finally:
        b.stop()
    b = Boot("2")
    try:
        check("BOOT2_READY", b.wait_for("[NVMe STORAGE] READY", 180))
        time.sleep(2)
        d = b.shot("gate2")
        check("GATE_AT_BOOT", pixel(d, 300, 300) == LOCK_FILL)
        m = len(b.serial())
        b.type_text("gui files\n")               # swallowed by the gate
        time.sleep(6)
        seg = b.serial()[m:]
        check("CMDS_SWALLOWED", "[WM] open files" not in seg and "[WM] unlock" not in seg)
        m = len(b.serial())
        b.type_text("1234\n")
        check("AUTH_OK2", b.wait_for("[WM] auth ok", 15, m))
        time.sleep(1)
        m = len(b.serial())
        b.type_text("gui files\n")               # now commands deliver again
        check("DELIVERED_AFTER_AUTH", b.wait_for("[WM] open files", 15, m))
        b.click(300, 100)
        time.sleep(1)
        m = len(b.serial())
        b.type_text("storagetest\n")
        check("STORAGE_PASS", b.wait_for("[NVMe STORAGE TEST] PASS", 60, m))
        print(f"artifacts: {TMP}")
    finally:
        b.stop()
    ok = all(checks)
    print(f"QEMU O23 TEST: {'PASS' if ok else 'FAIL'} ({sum(checks)}/{len(checks)} checks)")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
