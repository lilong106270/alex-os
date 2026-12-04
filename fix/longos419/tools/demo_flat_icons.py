#!/usr/bin/env python3
"""Flat-icons step: same-camera before/after stills + closing demo.

GOP-only rig (std VGA, same as demo_wallpaper). Usage:
  demo_flat_icons.py before   - stills only, current build
  demo_flat_icons.py after    - stills + results/demo-flat-icons.mp4

Scenes (identical camera path both runs): lock screen -> unlock ->
desktop -> start menu -> Files -> Browser -> Settings -> Editor ->
AI Chat -> desktop hold. Stills land in the flat-icons checkpoint
dir as still-<mode>-<scene>.ppm; the after run also encodes the
~70 s demo video from continuous screendump frames.
"""
import os, shutil, socket, subprocess, sys, threading, time

MODE = sys.argv[1] if len(sys.argv) > 1 else "after"
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
CKPT = os.path.expanduser("~/workspace/.scratch-o61/flat-icons")
BASE = os.path.join(CKPT, f"demo-{MODE}")
if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)
LOG = f"{BASE}/serial.log"
SOCK1 = f"{BASE}/mon1.sock"
SOCK2 = f"{BASE}/mon2.sock"
SOCK3 = f"{BASE}/mon3.sock"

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
         "-monitor", f"unix:{SOCK2},server=on,wait=off",
         "-monitor", f"unix:{SOCK3},server=on,wait=off", "-no-reboot"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    mon = Mon(SOCK1)
    mon2 = Mon(SOCK2)
    mon3 = Mon(SOCK3)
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
    _cap = None
    if MODE == "after":
        _cap = threading.Thread(target=_capture, daemon=True)
        _cap.start()

    def still(name):
        path = os.path.join(CKPT, f"still-{MODE}-{name}.ppm")
        mon3.cmd(f"screendump {path}", 0.8)
        print("still:", path, flush=True)

    checks = []
    try:
        ok = wait_for("[NVMe STORAGE] READY", 240)
        print("boot READY:", ok, flush=True)
        checks.append(ok)
        time.sleep(6)                       # lock screen
        still("lock")
        mon.click(640, 400)                 # unlock
        ok = wait_for("[WM] unlock", 30)
        print("unlock:", ok, flush=True)
        checks.append(ok)
        time.sleep(4)                       # desktop with icon strip
        still("desktop")
        mon.click(48, 785)                  # start menu
        time.sleep(3)
        still("menu")
        m = len(serial())
        mon.click(396, 465)                 # Files tile
        ok = wait_for("[WM] open files", 30, m)
        print("files open:", ok, flush=True)
        checks.append(ok)
        time.sleep(3)
        still("files")
        mon.click(943, 122)                 # close Files
        time.sleep(2.5)
        mon.click(48, 785)
        time.sleep(2.5)
        m = len(serial())
        mon.click(240, 533)                 # Browser tile
        ok = wait_for("[WM] open browser", 30, m)
        print("browser open:", ok, flush=True)
        checks.append(ok)
        time.sleep(4)
        still("browser")
        mon.click(933, 58)                  # close Browser
        time.sleep(2.5)
        mon.click(48, 785)
        time.sleep(2.5)
        m = len(serial())
        mon.click(396, 601)                 # Settings tile
        ok = wait_for("[WM] open settings", 30, m)
        print("settings open:", ok, flush=True)
        checks.append(ok)
        time.sleep(3)
        still("settings")
        mon.click(1013, 202)                # close Settings
        time.sleep(2.5)
        mon.click(48, 785)
        time.sleep(2.5)
        m = len(serial())
        mon.click(84, 601)                  # Editor tile
        ok = wait_for("[WM] open editor", 30, m)
        print("editor open:", ok, flush=True)
        checks.append(ok)
        time.sleep(3)
        still("editor")
        mon.click(983, 102)                 # close Editor
        time.sleep(2.5)
        mon.click(48, 785)
        time.sleep(2.5)
        m = len(serial())
        mon.click(84, 669)                  # AI Chat tile
        ok = wait_for("[WM] open ai", 30, m)
        print("ai open:", ok, flush=True)
        checks.append(ok)
        time.sleep(3)
        still("ai")
        mon.click(1073, 132)                # close AI
        time.sleep(2.5)
        mon.move(640, 200)
        time.sleep(5)                       # hold on the desktop
        still("desktop-final")
        print(f"RESULT: {sum(checks)}/{len(checks)} PASS", flush=True)
    finally:
        _stop.set()
        if _cap:
            _cap.join(timeout=5)
        n = _nf[0]
        print(f"frames: {n}", flush=True)
        if n:
            OUT = os.path.expanduser("~/workspace/longos-419/results/demo-flat-icons.mp4")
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
