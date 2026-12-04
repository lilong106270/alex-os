#!/usr/bin/env python3
"""P7 closing demo: real screen recording of Alex OS in QEMU.
Boots, unlocks, and from the Terminal runs: the P6 flagship GTK3
hello on the guest compositor (shown/clicked/key-pressed for real,
continuity proof), then the P7 long-tail live on the terminal -
probe171 (alias/recycle/churn/meminfo semantics from the P7
kernel-tail steps) run for real, plus `update` dual-slot state
and `net` status. A capture thread screendumps ~1 frame/s on a
second monitor socket; frames are encoded to
results/demo-p7.mp4 at 2560x1440, targeting ~80 s (the session
itself runs longer - playback is time-compressed, every operation
is real)."""
import os, shutil, socket, subprocess, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BASE = os.path.expanduser("~/workspace/.scratch-o61/demo-p7")
if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)
LOG = f"{BASE}/serial.log"
SOCK1 = f"{BASE}/mon1.sock"
SOCK2 = f"{BASE}/mon2.sock"
FRAMES = f"{BASE}/frames"
os.makedirs(FRAMES)
OUT = os.path.join(ROOT, "..", "..", "results", "demo-p7.mp4")


class Mon:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(path)
        self.pos = (640, 400)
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

    def click(self, x, y):
        px, py = self.pos
        self.cmd(f"mouse_move {x - px} {y - py}", 0.4)
        self.pos = (x, y)
        time.sleep(1.4)                    # let the pointer settle (o18 lesson)
        self.cmd("mouse_button 1", 0.25)
        time.sleep(0.35)
        self.cmd("mouse_button 0", 0.25)
        time.sleep(0.5)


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
      "_": "shift-minus", "$": "shift-4", "(": "shift-9", ")": "shift-0",
      "+": "shift-equal", "*": "shift-8", "|": "shift-backslash",
      "?": "shift-slash", '"': "shift-apostrophe", "'": "apostrophe",
      "&": "shift-7", "%": "shift-5", "@": "shift-2",
      ":": "shift-semicolon", "=": "equal", ";": "semicolon",
      "\\": "backslash", ">": "shift-dot", "<": "shift-comma",
      ",": "comma", "#": "shift-3", "!": "shift-1",
      "{": "shift-bracket_left", "}": "shift-bracket_right",
      "[": "bracket_left", "]": "bracket_right", "~": "shift-grave",
      "`": "grave", "^": "shift-6"}


def key_of(ch):
    if ch in KM:
        return KM[ch]
    if ch.isupper():
        return "shift-" + ch.lower()
    return ch


def seat_move(mon, x, y, settle=2.5):
    px, py = mon.pos
    while px != x or py != y:
        dx = max(-150, min(150, x - px))
        dy = max(-150, min(150, y - py))
        mon.cmd(f"mouse_move {dx} {dy}", 0.3)
        px += dx
        py += dy
        time.sleep(0.5)
    mon.pos = (x, y)
    time.sleep(settle)


def seat_click(mon, x, y):
    seat_move(mon, x, y, 2.5)
    mon.cmd("mouse_button 1", 0.25)
    time.sleep(1.6)   # hold: guarantees a seat round samples the press
    mon.cmd("mouse_button 0", 0.25)
    time.sleep(1.0)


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
    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE   # maker staging must stay off the 512MB /tmp tmpfs
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{BASE}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{BASE}/ext2-data.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{BASE}/vars.fd"])
    p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg",
        "-smp", "4", "-cpu", "max", "-m", "1024",
        "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
        "-drive", f"if=pflash,format=raw,file={BASE}/vars.fd",
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={BASE}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={BASE}/ext2-data.raw",
        "-device", "nvme,serial=LONGOSP7DEMO,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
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

    def type_text(text, pace=0.30):
        for ch in text:
            mon.key(key_of(ch))
            time.sleep(pace)

    def launch(cmd, tag, budget):
        # Typed lines can lose a character or the Enter on the PS/2
        # path; the failure is invisible on serial (ush complains to
        # the screen only). Verify via the app's STARTED marker:
        # nudge Enter once, and retype the whole line only if no LX
        # binary even loaded.
        m = len(serial())
        type_text(cmd + "\n")
        if wait_for(f"{tag} STARTED", budget, m):
            return m
        mon.key("ret")
        time.sleep(2)
        if wait_for(f"{tag} STARTED", 60, m):
            return m
        if "interp loaded" in serial()[m:]:
            wait_for(f"{tag} STARTED", budget, m)
            return m
        m = len(serial())
        type_text(cmd + "\n")
        wait_for(f"{tag} STARTED", budget, m)
        return m

    def show_app(cmd, tag, started_budget):
        m = launch(cmd, tag, started_budget)
        print(tag, "shown:", wait_for(f"{tag} SHOWN", started_budget, m), flush=True)
        time.sleep(10)                     # window on camera
        seat_click(mon, 260, 224)          # the app's button
        print(tag, "clicked:", wait_for(f"{tag} CLICKED", 90, m), flush=True)
        mon.key("a")
        print(tag, "key:", wait_for(f"{tag} KEY", 90, m), flush=True)
        print(tag, "done:", wait_for(f"{tag} DONE OK", 90, m), flush=True)
        time.sleep(25)                     # post-session settle: window close +
                                           # focus handoff finish before any typing
        seat_click(mon, 400, 500)          # refocus the Terminal (stepped move: one big
        time.sleep(1.5)                    # PS/2 jump >255 desyncs the packet stream)

    try:
        print("boot:", wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240), flush=True)
        time.sleep(5)                      # lock screen on camera
        mon.click(640, 400)                # click unlocks
        print("unlock:", wait_for("[WM] unlock", 30), flush=True)
        time.sleep(2.5)
        mon.click(400, 500)                # focus the Terminal window
        time.sleep(1.5)
        show_app("lxrun /wlrun /gtkhello", "GHELLO", 240)
        # p171 typing can be lost on the PS/2 path (ush errors go to the
        # screen only, and /p171 was verified present in the demo disk):
        # verify the probe itself started (static probes print no
        # "[LX] interp loaded") and retype (submitting any partial
        # line first); a later attempt lands after focus has settled
        # instead of burning the whole 180 s budget on a dead wait.
        m = len(serial())
        loaded = False
        for _attempt in range(3):
            type_text("lxrun /p171\n")
            if wait_for("P171 ", 60, m):
                loaded = True
                break
            type_text("\n")
            time.sleep(1)
            m = len(serial())
        print("p171 loaded:", loaded, flush=True)
        print("p171:", wait_for("P171 DONE", 300, m) if loaded else False, flush=True)
        time.sleep(6)                      # probe verdict on camera
        type_text("update\n")
        time.sleep(6)                      # dual-slot state on camera
        type_text("net\n")
        time.sleep(8)                      # net status on camera
        print("finale done", flush=True)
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
    fps = max(1.0, n / 80.0)
    subprocess.check_call(["ffmpeg", "-y", "-framerate", f"{fps:.3f}",
                           "-i", f"{FRAMES}/f%04d.ppm",
                           "-vf", "scale=2560:1440:flags=lanczos:force_original_aspect_ratio=decrease,pad=2560:1440:(ow-iw)/2:(oh-ih)/2,format=yuv420p",
                           "-c:v", "libx264", "-crf", "20",
                           OUT], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    print("wrote", OUT, os.path.getsize(OUT), flush=True)


if __name__ == "__main__":
    main()
