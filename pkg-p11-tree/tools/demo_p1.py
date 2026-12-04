#!/usr/bin/env python3
"""P1 closing demo: real screen recording of Alex OS in QEMU.
Boots to the lock screen, unlocks by click, focuses the Terminal
window, and runs the unmodified Ubuntu coreutils (ls/cat/cp) through
lxrun - the P1 milestone in action. A capture thread screendumps
~1 frame/s on a second monitor socket; frames are encoded to
results/demo-p1.mp4 at a rate targeting ~55 s of video."""
import os, shutil, socket, subprocess, sys, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
os.environ["ANDROID_DISK_GLIBC"] = "1"
os.environ["ANDROID_DISK_GLIBC_STD"] = "1"
os.environ["ANDROID_DISK_LD"] = "1"
BASE = os.path.expanduser("~/workspace/.scratch-o61/demo-p1")
if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)
LOG = f"{BASE}/serial.log"
SOCK1 = f"{BASE}/mon1.sock"
SOCK2 = f"{BASE}/mon2.sock"
FRAMES = f"{BASE}/frames"
os.makedirs(FRAMES)
OUT = os.path.join(ROOT, "..", "..", "results", "demo-p1.mp4")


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
        self.drain()

    def key(self, k, hold=200):
        self.cmd(f"sendkey {k} {hold}", 0.08)


def serial():
    try:
        with open(LOG, "rb") as fh:
            return fh.read().decode("utf-8", errors="replace")
    except OSError:
        return ""


def wait_for(needle, timeout):
    t0 = time.time()
    while time.time() - t0 < timeout:
        if needle in serial():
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


stop = threading.Event()
nframes = [0]


def capture(mon2):
    i = 0
    while not stop.is_set():
        mon2.cmd(f"screendump {FRAMES}/f{i:04d}.ppm", 0.55)
        i += 1
        nframes[0] = i
        stop.wait(0.45)


def main():
    tree = os.path.expanduser("~/workspace/.scratch-a2/bionic")
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{BASE}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_android_disk.py"),
                           "--root", tree, "--out", f"{BASE}/android-data.raw"],
                          stdout=subprocess.DEVNULL)
    subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{BASE}/vars.fd"])
    p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg",
        "-cpu", "qemu64", "-m", "512",
        "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
        "-drive", f"if=pflash,format=raw,file={BASE}/vars.fd",
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={BASE}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={BASE}/android-data.raw",
        "-device", "nvme,drive=d1,serial=LONGOSP1DEMO",
        "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
        "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
        "-monitor", f"unix:{SOCK1},server=on,wait=off",
        "-monitor", f"unix:{SOCK2},server=on,wait=off", "-no-reboot"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    mon = Mon(SOCK1)
    mon2 = Mon(SOCK2)
    cap = threading.Thread(target=capture, args=(mon2,), daemon=True)
    cap.start()

    def type_text(text, pace=0.32):
        for ch in text:
            mon.key(key_of(ch))
            time.sleep(pace)

    def click(x, y):
        mon.cmd(f"mouse_move {x - 640} {y - 400}", 0.4)
        # relative moves are tracked from center start; use absolute-ish steps
        mon.cmd("mouse_button 1", 0.25)
        time.sleep(0.35)
        mon.cmd("mouse_button 0", 0.25)
        time.sleep(0.5)

    try:
        print("boot:", wait_for("[NVMe STORAGE] READY", 240), flush=True)
        time.sleep(5)                      # lock screen on camera
        click(640, 400)                    # click unlocks
        time.sleep(2.5)
        click(400, 500)                    # focus the Terminal window
        time.sleep(1.5)
        type_text("lxrun /usr/bin/ls -1 /system/bin\n")
        time.sleep(7)
        type_text("lxrun /usr/bin/cat /linkerconfig/ld.config.txt\n")
        time.sleep(7)
        type_text("lxrun /usr/bin/cp /linkerconfig/ld.config.txt /c.txt\n")
        time.sleep(6)
        type_text("lxrun /usr/bin/cat /c.txt\n")
        time.sleep(8)
        print("serial tail ok:", "dir.system = /system/bin" in serial(), flush=True)
    finally:
        stop.set()
        cap.join(timeout=5)
        try:
            mon.cmd("quit", 0.3)
        except OSError:
            pass
        time.sleep(1)
        p.terminate()
    n = nframes[0]
    print(f"frames: {n}", flush=True)
    fps = max(1.0, n / 55.0)
    subprocess.check_call(["ffmpeg", "-y", "-framerate", f"{fps:.3f}",
                           "-i", f"{FRAMES}/f%04d.ppm",
                           "-c:v", "libx264", "-pix_fmt", "yuv420p", "-crf", "23",
                           OUT], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    print("wrote", OUT, os.path.getsize(OUT), flush=True)


if __name__ == "__main__":
    main()
