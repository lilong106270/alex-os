#!/usr/bin/env python3
"""Wallpaper step closing demo: real screen recording on the final
build. GOP-only rig (std VGA, same as demo_jsstack). Scenes: lock
screen -> unlock -> Settings -> Display page -> pick Twilight
gradient wallpaper (desktop repaints instantly) -> close Settings
-> reopen -> pick Hills wallpaper -> close -> start menu open/close
over the pattern (no ghost) -> hold on the desktop. Encoded to
results/demo-wallpaper.mp4 (~70 s playback, time-compressed; every
operation is real).
"""
import os, shutil, socket, subprocess, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BASE = os.path.expanduser("~/workspace/.scratch-o61/demo-wallpaper")
if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)
LOG = f"{BASE}/serial.log"
SOCK1 = f"{BASE}/mon1.sock"
SOCK2 = f"{BASE}/mon2.sock"

class Mon:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        deadline = time.time() + 60
        while True:
            try:
                self.s.connect(path)
                break
            except OSError:
                if time.time() > deadline:
                    raise
                time.sleep(0.3)
        self.pos = [640, 400]
        self.drain()
    def drain(self):
        self.s.settimeout(0.2)
        try:
            while True:
                if not self.s.recv(65536):
                    break
        except OSError:
            pass
    def cmd(self, c, wait=0.12):
        try:
            self.s.sendall((c + "\n").encode())
        except OSError:
            return
        time.sleep(wait)
        self.drain()
    def move(self, x, y, settle=0.0):
        while self.pos[0] != x or self.pos[1] != y:
            dx = max(-140, min(140, x - self.pos[0]))
            dy = max(-140, min(140, y - self.pos[1]))
            self.cmd(f"mouse_move {dx} {dy}", 0.25)
            self.pos[0] += dx
            self.pos[1] += dy
            time.sleep(0.3)
        if settle:
            time.sleep(settle)
    def click(self, x, y, settle=2.0):
        self.move(x, y, settle)
        self.cmd("mouse_button 1", 0.25)
        time.sleep(0.35)
        self.cmd("mouse_button 0", 0.25)
        time.sleep(0.6)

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

def main():
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{BASE}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_nvme_test_disk.py"),
                           "--out", f"{BASE}/nvme-data.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{BASE}/vars.fd"])
    p = subprocess.Popen(
        ["qemu-system-x86_64", "-machine", "q35,accel=tcg",
         "-cpu", "qemu64", "-m", "1024",
         "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
         "-drive", f"if=pflash,format=raw,file={BASE}/vars.fd",
         "-drive", f"if=ide,index=0,media=disk,format=raw,file={BASE}/boot.raw",
         "-drive", f"if=none,id=d1,format=raw,file={BASE}/nvme-data.raw",
         "-device", "nvme,drive=d1,serial=LONGOSWPDEMO",
         "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
         "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
         "-monitor", f"unix:{SOCK1},server=on,wait=off",
         "-monitor", f"unix:{SOCK2},server=on,wait=off", "-no-reboot"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    mon = Mon(SOCK1)
    mon2 = Mon(SOCK2)
    FRAMES = f"{BASE}/frames"
    os.makedirs(FRAMES, exist_ok=True)
    _stop = threading.Event()
    _nf = [0]
    def _capture():
        i = 0
        while not _stop.is_set():
            mon2.cmd(f"screendump {FRAMES}/f{i:04d}.ppm", 0.55)
            i += 1
            _nf[0] = i
            _stop.wait(0.45)
    _cap = threading.Thread(target=_capture, daemon=True)
    _cap.start()

    checks = []
    try:
        ok = wait_for("[NVMe STORAGE] READY", 240)
        print("boot READY:", ok, flush=True)
        checks.append(ok)
        time.sleep(6)                       # lock screen
        mon.click(640, 400)                 # unlock
        print("unlock:", wait_for("[WM] unlock", 30), flush=True)
        time.sleep(4)                       # default desktop
        mon.click(48, 785)                  # start menu
        time.sleep(3)
        mon.click(396, 601)                 # Settings tile
        ok = wait_for("[WM] open settings", 30)
        print("settings open:", ok, flush=True)
        checks.append(ok)
        time.sleep(3.5)
        mon.click(520, 265)                 # Display page
        time.sleep(3)
        m = len(serial())
        mon.click(616, 402)                 # wallpaper: Twilight gradient
        ok = wait_for("[WM] bg set", 30, m)
        print("twilight set:", ok, flush=True)
        checks.append(ok)
        time.sleep(4)                       # gradient desktop around Settings
        mon.click(1013, 202)                # close Settings
        time.sleep(4)                       # full gradient desktop
        mon.click(48, 785)
        time.sleep(3)
        mon.click(396, 601)                 # Settings again
        time.sleep(3.5)
        mon.click(520, 265)                 # Display page
        time.sleep(2.5)
        m = len(serial())
        mon.click(728, 402)                 # wallpaper: Hills
        ok = wait_for("[WM] bg set", 30, m)
        print("hills set:", ok, flush=True)
        checks.append(ok)
        time.sleep(4)
        mon.click(1013, 202)                # close Settings
        time.sleep(3.5)
        mon.click(48, 785)                  # start menu over the hills
        time.sleep(3.5)
        mon.click(900, 400)                 # close menu - no ghost
        time.sleep(3)
        mon.move(640, 740)
        time.sleep(6)                       # hold on the hills desktop
        print(f"RESULT: {sum(checks)}/{len(checks)} PASS", flush=True)
    finally:
        _stop.set()
        _cap.join(timeout=5)
        n = _nf[0]
        print(f"frames: {n}", flush=True)
        if n:
            OUT = os.path.expanduser("~/workspace/longos-419/results/demo-wallpaper.mp4")
            fps = max(1.0, n / 70.0)
            subprocess.check_call(["ffmpeg", "-y", "-framerate", f"{fps:.3f}",
                "-i", f"{FRAMES}/f%04d.ppm",
                "-vf", "scale=2560:1440:flags=lanczos:force_original_aspect_ratio=decrease,pad=2560:1440:(ow-iw)/2:(oh-ih)/2,format=yuv420p",
                "-c:v", "libx264", "-crf", "20", OUT],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            print("wrote", OUT, os.path.getsize(OUT), flush=True)
        try:
            mon.cmd("quit")
        except Exception:
            pass
        try:
            p.wait(timeout=10)
        except Exception:
            p.kill()

if __name__ == "__main__":
    main()
