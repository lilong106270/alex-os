#!/usr/bin/env python3
"""QEMU O20 acceptance: right-click context menus + rename prompt.
Desktop menu creates a folder and a file in the root; the Files
window (inside that folder) creates another file; right-clicking
the file's row renames it through the modal prompt (verified via
ush ls), then deletes it (verified the same way)."""
import os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o20-", dir="/tmp")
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
        # walk in <=500 px segments: PS/2 packets drain slowly (O19)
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

    def rclick(self, tx, ty):
        self.move_to(tx, ty)
        self.cmd("mouse_button 2", 0.25)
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
        "-device", "nvme,drive=d1,serial=LONGOSO20",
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
        d = shot("boot")
        bg = pixel(d, 640, 60)
        m = len(serial())
        mon.rclick(500, 200)                     # bare desktop
        check("CTX_DESKTOP", wait_for("[WM] ctx open desktop", 15, m))
        time.sleep(1)
        d = shot("ctx")
        check("CTX_INK", pixel(d, 560, 300) != bg)
        m = len(serial())
        mon.click(592, 240)                      # New Folder (item 1)
        check("CTX_NEWFOLDER", wait_for("[WM] ctx new folder /NEWDIR", 15, m))
        mon.rclick(500, 200)
        time.sleep(1)
        m = len(serial())
        mon.click(592, 216)                      # New File (item 0)
        check("CTX_NEWFILE", wait_for("[WM] ctx new file /NEW.TXT", 15, m))
        # click-away closes a fresh menu without acting
        mon.rclick(500, 200)
        check("CTX_REOPEN", wait_for("[WM] ctx open desktop", 15))
        m = len(serial())
        mon.click(300, 100)                      # bare desktop elsewhere
        check("CTX_CLICKAWAY", wait_for("[WM] ctx close", 15, m))
        # enter the new folder and work inside Files
        type_text("cd /NEWDIR\n")
        time.sleep(1)
        mon.click(48, 785)                       # launcher
        time.sleep(1)
        m = len(serial())
        mon.click(396, 539)                      # Files tile
        check("FILES_OPEN", wait_for("[WM] open files", 15, m))
        time.sleep(1)
        m = len(serial())
        mon.rclick(600, 300)                     # empty area of Files
        check("CTX_FILES_EMPTY", wait_for("[WM] ctx open files", 15, m))
        time.sleep(1)
        m = len(serial())
        mon.click(692, 316)                      # New File (item 0)
        check("CTX_FILES_NEWFILE", wait_for("[WM] ctx new file /NEWDIR/NEW.TXT", 15, m))
        time.sleep(1)
        m = len(serial())
        mon.rclick(600, 197)                     # the file's row (row 0 is "..")
        check("CTX_FILES_ROW", wait_for("[WM] ctx open files", 15, m))
        time.sleep(1)
        m = len(serial())
        mon.click(692, 237)                      # Rename (item 1)
        check("CTX_RENAME_OPEN", wait_for("[WM] ctx rename", 15, m))
        time.sleep(1)
        d = shot("prompt")
        check("PRM_INK", pixel(d, 640, 288) != bg)
        for _ in range(8):                       # clear the prefilled name
            mon.key("backspace")
            time.sleep(0.25)
        type_text("NOTE.TXT")
        m = len(serial())
        mon.key("ret")
        check("CTX_RENAMED", wait_for("[WM] ctx renamed", 15, m))
        time.sleep(1)
        # verify with ush: NOTE.TXT listed, NEW.TXT gone
        mon.click(155, 785)                      # Terminal taskbar button
        time.sleep(1)
        type_text("ush\n")
        check("USH_RUNNING", wait_for("ush: ring-3 shell", 30))
        time.sleep(1)
        m = len(serial())
        type_text("ls /NEWDIR\n")
        ok = wait_for("NOTE.TXT", 20, m)
        check("LS_SHOWS_NEW", ok and "NEW.TXT" not in serial()[m:].replace("NOTE.TXT", ""))
        # delete the file from the Files window
        mon.click(378, 785)                      # Files taskbar button
        time.sleep(1)
        m = len(serial())
        mon.rclick(600, 197)
        check("CTX_ROW_AGAIN", wait_for("[WM] ctx open files", 15, m))
        time.sleep(1)
        m = len(serial())
        mon.click(692, 261)                      # Delete (item 2)
        check("CTX_DELETE", wait_for("[WM] ctx delete /NEWDIR/NOTE.TXT", 15, m))
        time.sleep(1)
        mon.click(155, 785)                      # back to the terminal (ush focused)
        time.sleep(1)
        m = len(serial())
        type_text("ls /NEWDIR\n")
        time.sleep(3)
        check("LS_GONE", "NOTE.TXT" not in serial()[m:])
        type_text("exit\n")
        time.sleep(2)
        mon.click(300, 100)                      # kernel focus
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
    print(f"QEMU O20 TEST: {'PASS' if ok else 'FAIL'} ({sum(checks)}/{len(checks)} checks)")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
