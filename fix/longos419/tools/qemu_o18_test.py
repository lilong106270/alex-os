#!/usr/bin/env python3
"""QEMU O18 acceptance: Ubuntu-style launcher + desktop icons.
Start menu is now a grid panel (wide-panel pixel change, hover
highlight changes a tile's fill), Files and Settings tiles open
their apps. Desktop icons: one click selects only ([WM] icon
select, no open), a quick second click opens, a click on empty
desktop clears the selection (icon fill pixel reverts)."""
import os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o18-", dir="/tmp")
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
        self.cmd(f"mouse_move {tx - self.pos[0]} {ty - self.pos[1]}", 0.35)
        self.pos = [tx, ty]
        time.sleep(0.4)

    def click(self, tx, ty):
        self.move_to(tx, ty)
        self.cmd("mouse_button 1", 0.25)
        time.sleep(0.4)
        self.cmd("mouse_button 0", 0.25)

    def dblclick(self, tx, ty):
        self.move_to(tx, ty)
        self.cmd("mouse_button 1", 0.2); time.sleep(0.15); self.cmd("mouse_button 0", 0.2)
        time.sleep(0.15)
        self.cmd("mouse_button 1", 0.2); time.sleep(0.15); self.cmd("mouse_button 0", 0.2)


def serial():
    try:
        with open(LOG, "rb") as fh:
            return fh.read().decode("utf-8", errors="replace")
    except OSError:
        return ""


def wait_for(needle, timeout, since=0, count=1):
    t0 = time.time()
    while time.time() - t0 < timeout:
        if serial()[since:].count(needle) >= count:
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
        "-device", "nvme,drive=d1,serial=LONGOSO18",
        "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
        "-monitor", f"unix:{SOCK},server=on,wait=off", "-no-reboot"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    mon = Mon(SOCK)

    def type_text(text):
        for ch in text:
            mon.key(key_of(ch))

    try:
        check("BOOT_READY", wait_for("[SCHED] preemptive", 180))
        time.sleep(2)
        mon.cmd(f"screendump {TMP}/desk.ppm", 1.2)
        bg_at_panel = pixel(f"{TMP}/desk.ppm", 400, 500)
        m = len(serial())
        mon.click(48, 785)                       # start block
        check("MENU_OPEN", wait_for("[WM] menu open", 15, m))
        time.sleep(1)
        mon.cmd(f"screendump {TMP}/menu.ppm", 1.2)
        check("MENU_WIDE_PANEL", pixel(f"{TMP}/menu.ppm", 400, 500) != bg_at_panel)
        tile_px_before = pixel(f"{TMP}/menu.ppm", 170, 580)
        mon.move_to(240, 607)                    # hover the Browser tile
        time.sleep(1)
        mon.cmd(f"screendump {TMP}/hover.ppm", 1.2)
        check("TILE_HOVER", pixel(f"{TMP}/hover.ppm", 170, 580) != tile_px_before)
        m = len(serial())
        mon.click(396, 539)                      # Files tile
        check("TILE_FILES_OPENS", wait_for("[WM] open files", 15, m))
        time.sleep(1)
        m = len(serial())
        mon.click(48, 785)                       # reopen menu
        check("MENU_REOPEN", wait_for("[WM] menu open", 15, m))
        time.sleep(0.8)
        m = len(serial())
        mon.click(396, 675)                      # Settings tile
        check("TILE_SETTINGS_OPENS", wait_for("[WM] open settings", 15, m))
        time.sleep(1)
        # desktop icons: select, then double-click opens
        m = len(serial())
        mon.click(1220, 240)                     # Files icon, single click
        check("ICON_SELECT", wait_for("[WM] icon select 2", 15, m))
        time.sleep(1.6)
        check("ICON_NOT_OPENED", "[WM] open files" not in serial()[m:])
        mon.cmd(f"screendump {TMP}/sel.ppm", 1.2)
        sel_px = pixel(f"{TMP}/sel.ppm", 1182, 208)
        m = len(serial())
        mon.dblclick(1220, 240)
        check("ICON_DBLCLICK_OPENS", wait_for("[WM] open files", 15, m))
        time.sleep(1)
        mon.click(300, 60)                       # empty desktop
        time.sleep(1)
        mon.cmd(f"screendump {TMP}/desel.ppm", 1.2)
        check("ICON_DESELECT", pixel(f"{TMP}/desel.ppm", 1182, 208) != sel_px)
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
    print(f"QEMU O18 TEST: {'PASS' if ok else 'FAIL'} ({sum(checks)}/{len(checks)} checks)")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
