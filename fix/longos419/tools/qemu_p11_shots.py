#!/usr/bin/env python3
"""P11 close-out: UI before/after screenshot harness.

GOP-only boot (std VGA) so screendump pixels are the real GOP
framebuffer. Six fixed scenes, same script for the baseline build
and the modernized build:

  01-desktop   bare desktop (top bar, icons, taskbar)
  02-menu      start menu open
  03-overlap   Files + System windows overlapping
  04-settings  Settings window (Appearance page: themes)
  05-browser   Browser window (chrome: tabs + address bar)
  06-editor    Editor window

Usage: SHOTS_DIR=<outdir> python3 qemu_p11_shots.py
Writes <outdir>/NN-name.png + serial.log; prints per-shot palette
histogram lines and a final RESULT line.
"""
import functools, os, subprocess, sys, time, socket

print = functools.partial(print, flush=True)
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.expanduser("~/workspace/longos-419/fix/longos419")
OUT = os.environ.get("SHOTS_DIR", "/tmp/p11-shots")
STATE = OUT + "-state"

HALT_RES = ["park-offstack", "bad-faddr", "[SFRAME]", "cross-idle",
            "cur-mismatch", "cpu_index-miss", "halting", "kernel fault"]
KM = {"\n": "ret", " ": "spc", "/": "slash", ".": "dot", "-": "minus",
      "_": "shift-minus", ":": "shift-semicolon", "=": "equal"}

def key_of(ch):
    if ch in KM: return KM[ch]
    if ch.isupper(): return "shift-" + ch.lower()
    return ch

class Mon:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(path)
        self.drain()
    def drain(self):
        self.s.settimeout(0.2)
        try:
            while True:
                if not self.s.recv(4096): break
        except socket.timeout:
            pass
    def cmd(self, c):
        self.s.sendall((c + "\n").encode())
        time.sleep(0.05)
        self.drain()
    def key(self, k):
        self.cmd(f"sendkey {k}")
    def move(self, x, y):
        if not hasattr(self, "pos"): self.pos = [640, 400]
        dx, dy = x - self.pos[0], y - self.pos[1]
        if dx or dy:
            self.cmd(f"mouse_move {dx} {dy}")
            self.pos = [x, y]
    def click(self, x, y, settle=1.5):
        self.move(x, y)
        time.sleep(settle)
        self.cmd("mouse_button 1")
        time.sleep(0.15)
        self.cmd("mouse_button 0")
        time.sleep(0.3)
    def screendump(self, path):
        self.cmd(f"screendump {path}")
        time.sleep(0.6)

class Boot:
    def __init__(self, state):
        self.state = state
        os.makedirs(state, exist_ok=True)
        subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{state}/vars.fd"])
        self.log = f"{state}/serial.log"
        if os.path.exists(self.log): os.remove(self.log)
        self.sock = f"{state}/mon.sock"
        self.p = subprocess.Popen(
            ["qemu-system-x86_64", "-machine", "q35,accel=tcg",
             "-cpu", "qemu64", "-m", "1024",
             "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
             "-drive", f"if=pflash,format=raw,file={state}/vars.fd",
             "-drive", f"if=ide,index=0,media=disk,format=raw,file={state}/boot.raw",
             "-drive", f"if=none,id=d1,format=raw,file={state}/nvme-data.raw",
             "-device", "nvme,drive=d1,serial=LONGOSP11",
             "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
             "-display", "none", "-vga", "std", "-serial", f"file:{self.log}",
             "-monitor", f"unix:{self.sock},server=on,wait=off", "-no-reboot"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(1)
        self.mon = Mon(self.sock)
    def serial(self):
        try:
            with open(self.log, "rb") as fh:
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
    def type_text(self, text, pace=0.30):
        for ch in text:
            self.mon.key(key_of(ch))
            time.sleep(pace)
    def stop(self):
        try: self.mon.cmd("quit")
        except Exception: pass
        try: self.p.wait(timeout=10)
        except Exception: self.p.kill()

def read_ppm(path):
    with open(path, "rb") as fh:
        data = fh.read()
    parts = data.split(b"\n", 3)
    assert parts[0].strip() == b"P6", parts[0]
    w, h = (int(x) for x in parts[1].split())
    assert int(parts[2].split()[0]) == 255
    return w, h, parts[3]

def shot(b, name):
    ppm = f"{STATE}/{name}.ppm"
    b.mon.move(30, 400)
    time.sleep(0.4)
    b.mon.screendump(ppm)
    w, h, px = read_ppm(ppm)
    from PIL import Image
    img = Image.frombytes("RGB", (w, h), px)
    img.save(os.path.join(OUT, name + ".png"))
    # palette census: count pixels of the structural colors
    targets = {
        "bar_old 202838": (0x20, 0x28, 0x38), "bar_new 1b2634": (0x1b, 0x26, 0x34),
        "panel_old 18242e": (0x18, 0x24, 0x2e), "panel_new 1f2d3d": (0x1f, 0x2d, 0x3d),
        "pact_old 22384a": (0x22, 0x38, 0x4a), "pact_new 2c4258": (0x2c, 0x42, 0x58),
        "frame_old 5a6e7e": (0x5a, 0x6e, 0x7e), "frame_new 3e5064": (0x3e, 0x50, 0x64),
        "accent 00c8c8": (0x00, 0xc8, 0xc8),
        "close_old 7a2a2a": (0x7a, 0x2a, 0x2a), "close_new b03a30": (0xb0, 0x3a, 0x30),
        "shadow 0a0e13": (0x0a, 0x0e, 0x13),
        "title_old 005f73": (0x00, 0x5f, 0x73), "title_new 0e6b74": (0x0e, 0x6b, 0x74),
    }
    counts = {k: 0 for k in targets}
    inv = {v: k for k, v in targets.items()}
    for off in range(0, len(px) - 2, 3):
        t = (px[off], px[off + 1], px[off + 2])
        k = inv.get(t)
        if k: counts[k] += 1
    print(f"SHOT {name}: " + " ".join(f"{k.split()[0]}={v}" for k, v in counts.items() if v), flush=True)
    return counts

def main():
    os.makedirs(OUT, exist_ok=True)
    os.makedirs(STATE, exist_ok=True)
    subprocess.check_call(["python3", os.path.join(ROOT, "tools", "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{STATE}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(ROOT, "tools", "make_nvme_test_disk.py"),
                           "--out", f"{STATE}/nvme-data.raw"], stdout=subprocess.DEVNULL)
    b = Boot(STATE)
    ok = True
    try:
        if not b.wait_for("[NVMe STORAGE] READY", 240):
            print("BOOT_TIMEOUT"); return 1
        time.sleep(5)
        b.mon.click(640, 400)
        if not b.wait_for("[WM] unlock", 30):
            print("UNLOCK_TIMEOUT"); return 1
        time.sleep(2)
        shot(b, "01-desktop")
        b.mon.click(48, 785, settle=1.2)          # start block -> menu
        time.sleep(1.5)
        shot(b, "02-menu")
        b.type_text("gui files\n")
        time.sleep(2.5)
        b.type_text("gui system\n")
        time.sleep(3)
        shot(b, "03-overlap")
        b.type_text("gui close system\n")
        time.sleep(1.5)
        b.type_text("gui close files\n")
        time.sleep(1.5)
        b.type_text("gui settings\n")
        time.sleep(3)
        shot(b, "04-settings")
        b.type_text("gui close settings\n")
        time.sleep(1.5)
        b.type_text("gui browser\n")
        time.sleep(4)
        shot(b, "05-browser")
        b.type_text("gui close browser\n")
        time.sleep(1.5)
        b.type_text("edit\n")
        time.sleep(3)
        shot(b, "06-editor")
        seg = b.serial()
        halts = sum(seg.count(x) for x in HALT_RES)
        print(f"HALT_COUNT {halts}")
        ok = halts == 0
    finally:
        b.stop()
    print(f"RESULT {'PASS' if ok else 'FAIL'} shots in {OUT}")
    return 0 if ok else 1

if __name__ == "__main__":
    sys.exit(main())
