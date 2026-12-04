#!/usr/bin/env python3
"""JS-stack step closing demo: real screen recording on the final
build (JS budget 768 KiB, kernel thread stacks 1 MiB).

GOP-only rig (std VGA, no virtio-gpu - its scanout is not
screendump-visible, o149 lesson; same rig as demo_p11_ui). A
capture thread screendumps ~1 frame/s on the second monitor
socket; the session is driven on the first. Scenes: lock screen
-> unlock -> start menu -> Files -> System window overlap +
title-bar drag -> Settings theme switch -> Editor typing ->
Browser -> navigate to the deep-chain page (600-level recursive
render over a 700-deep DOM; crashed the page at the old 96 KiB
budget) and hold on its in-page OK banner. Encoded to
results/demo-jsstack.mp4 (~70 s playback, time-compressed; every
operation is real).
"""
import os, shutil, socket, subprocess, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BASE = os.path.expanduser("~/workspace/.scratch-o61/demo-jsstack")
SITE = os.path.expanduser("~/workspace/.scratch-o61/js-stack-eval/site")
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
    def key(self, k, hold=200):
        self.cmd(f"sendkey {k} {hold}", 0.08)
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
    def drag(self, x0, y0, x1, y1):
        self.move(x0, y0, 2.0)
        self.cmd("mouse_button 1", 0.3)
        time.sleep(0.8)
        steps = 6
        for i in range(1, steps + 1):
            self.move(x0 + (x1 - x0) * i // steps, y0 + (y1 - y0) * i // steps)
            time.sleep(0.5)
        time.sleep(0.6)
        self.cmd("mouse_button 0", 0.3)
        time.sleep(0.8)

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

KM = {"\n": "ret", " ": "spc", "/": "slash", ".": "dot", "-": "minus",
      "_": "shift-minus", ":": "shift-semicolon", "=": "equal"}
def key_of(ch):
    if ch in KM:
        return KM[ch]
    if ch.isupper():
        return "shift-" + ch.lower()
    return ch

def main():
    server = subprocess.Popen(["python3", os.path.join(SITE, "server.py")],
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    pre = subprocess.run(["curl", "-s", "-m", "5", "http://127.0.0.1:18321/demo.html"],
                         capture_output=True, text=True)
    print("site preflight:", "DEEP CHAIN RUNNING" in pre.stdout, flush=True)
    if "DEEP CHAIN RUNNING" not in pre.stdout:
        raise SystemExit("site preflight failed")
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
         "-device", "nvme,drive=d1,serial=LONGOSJSDEMO",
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

    def type_text(text, pace=0.30):
        for ch in text:
            mon.key(key_of(ch))
            time.sleep(pace)

    checks = []
    try:
        ok = wait_for("[NVMe STORAGE] READY", 240)
        print("boot READY:", ok, flush=True)
        checks.append(ok)
        time.sleep(6)                       # lock screen beat
        mon.click(640, 400)
        print("unlock:", wait_for("[WM] unlock", 30), flush=True)
        time.sleep(4)                       # desktop
        mon.click(48, 785)                  # start menu
        time.sleep(3.5)
        mon.click(396, 465)                 # Files tile
        print("files open:", wait_for("[WM] open files", 30), flush=True)
        time.sleep(3.5)
        type_text("gui system\n")           # overlap: System over Files
        print("system open:", wait_for("[WM] open system", 30), flush=True)
        time.sleep(4)
        mon.drag(700, 182, 640, 232)        # drag System by its title bar
        time.sleep(3)
        mon.click(903, 232)                 # System close box after drag
        time.sleep(2.5)
        mon.click(943, 122)                 # Files close box
        print("files closed:", wait_for("close files", 30), flush=True)
        time.sleep(2.5)
        mon.click(48, 785)                  # start menu again
        time.sleep(3)
        mon.click(396, 601)                 # Settings tile
        print("settings open:", wait_for("[WM] open settings", 30), flush=True)
        time.sleep(3.5)
        mon.click(674, 262)                 # theme: gold (live recolor)
        time.sleep(4)
        mon.click(618, 262)                 # theme: back to teal
        time.sleep(3.5)
        mon.click(1013, 202)                # Settings close box
        time.sleep(2.5)
        mon.click(48, 785)
        time.sleep(3)
        mon.click(84, 601)                  # Editor tile
        print("editor open:", wait_for("[WM] open editor", 30), flush=True)
        time.sleep(3)
        type_text("Alex OS 6.9 - JS stack\n768 KiB budget, deep chains OK.\n")
        time.sleep(3.5)
        mon.click(983, 102)                 # Editor close box
        time.sleep(2.5)
        type_text("gui browser\n")
        okb = wait_for("[WM] open browser", 30)
        print("browser open:", okb, flush=True)
        checks.append(okb)
        time.sleep(5)
        mark = len(serial())
        mon.click(300, 85)                  # address bar
        time.sleep(0.8)
        type_text("http://10.0.2.2:18321/demo.html\n")
        okd = wait_for("DEMO-CHAIN-DONE", 150, mark)
        print("deep chain page:", okd, flush=True)
        checks.append(okd)
        time.sleep(9)                       # hold on the OK banner page
        type_text("gui close browser\n")
        time.sleep(3)
        print(f"RESULT: {sum(checks)}/{len(checks)} PASS", flush=True)
    finally:
        _stop.set()
        _cap.join(timeout=5)
        n = _nf[0]
        print(f"frames: {n}", flush=True)
        if n:
            OUT = os.path.expanduser("~/workspace/longos-419/results/demo-jsstack.mp4")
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
        server.terminate()

if __name__ == "__main__":
    main()
