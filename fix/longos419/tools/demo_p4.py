#!/usr/bin/env python3
"""P4 closing demo: real screen recording of Alex OS in QEMU.
Boots from the ext2 root volume, unlocks, opens a real bash session
in the Terminal window and runs the P4 flagship service live: the
real nginx 1.26.3 (musl static) is config-tested, started, answers
HTTP 200 + 404 from the guest's own curl, survives a reload, and
quits cleanly. A capture thread screendumps ~1 frame/s on a second
monitor socket; frames are encoded to results/demo-p4.mp4 at
2560x1440, targeting ~80 s (the session itself runs longer -
playback is time-compressed, every operation is real)."""
import os, shutil, socket, subprocess, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BASE = os.path.expanduser("~/workspace/.scratch-o61/demo-p4")
if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)
LOG = f"{BASE}/serial.log"
SOCK1 = f"{BASE}/mon1.sock"
SOCK2 = f"{BASE}/mon2.sock"
FRAMES = f"{BASE}/frames"
os.makedirs(FRAMES)
OUT = os.path.join(ROOT, "..", "..", "results", "demo-p4.mp4")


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


stop = threading.Event()
nframes = [0]


def capture(mon2):
    i = 0
    while not stop.is_set():
        mon2.cmd(f"screendump {FRAMES}/f{i:04d}.ppm", 0.55)
        i += 1
        nframes[0] = i
        stop.wait(0.45)


NGX = "/usr/bin/nginx -c /etc/nginx.conf -p /tmp/ngx/"


def main():
    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE   # maker staging must stay off the 512MB /tmp tmpfs (rootdir > 530MiB since o91)
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{BASE}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{BASE}/ext2-data.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{BASE}/vars.fd"])
    p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg",
        "-cpu", "max", "-m", "1024",
        "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
        "-drive", f"if=pflash,format=raw,file={BASE}/vars.fd",
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={BASE}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={BASE}/ext2-data.raw",
        "-device", "nvme,serial=LONGOSP4DEMO,id=nv0",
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

    def run(text, marker, timeout=120, tries=2):
        # harness typing occasionally drops a character; every demo
        # command is idempotent, so verify by its output marker and
        # retype once on a miss. Markers live only in program output,
        # never in the typed echo.
        for _ in range(tries):
            m = len(serial())
            type_text(text + "\n")
            if wait_for(marker, timeout, m):
                return True
        return False

    try:
        print("boot:", wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240), flush=True)
        time.sleep(5)                      # lock screen on camera
        mon.click(640, 400)                # click unlocks
        print("unlock:", wait_for("[WM] unlock", 30), flush=True)
        time.sleep(2.5)
        mon.click(400, 500)                # focus the Terminal window
        time.sleep(1.5)
        m = len(serial())
        type_text("lxrun /usr/bin/bash\n")
        print("bash up:", wait_for("[LX] interp loaded: /lib64/ld-linux-x86-64.so.2", 240, m), flush=True)
        time.sleep(6)
        type_text("export HOME=/tmp\n")
        time.sleep(2)
        print("mkdir:", run("mkdir -p /tmp/ngx/logs /tmp/ngx/client_body_temp && echo MK$((40+2))", "MK42", 120), flush=True)
        time.sleep(1.5)
        print("conf:", run(f"{NGX} -t", "test is successful", 180), flush=True)
        time.sleep(2)
        print("start:", run(f"{NGX} && python3 -c \"import time; time.sleep(2)\" && echo UP$((40+2))", "UP42", 300), flush=True)
        time.sleep(2)
        print("http:", run("curl -s http://127.0.0.1:8080/index.html", "NGINX-PILOT-OK", 180), flush=True)
        time.sleep(2.5)
        print("404:", run("curl -s http://127.0.0.1:8080/nope", "404 Not Found", 180), flush=True)
        time.sleep(2.5)
        print("reload:", run(f"{NGX} -s reload && python3 -c \"import time; time.sleep(1)\" && curl -s http://127.0.0.1:8080/index.html", "NGINX-PILOT-OK", 300), flush=True)
        time.sleep(2.5)
        print("quit:", run(f"{NGX} -s quit && python3 -c \"import time; time.sleep(2)\"; ls /tmp/ngx/nginx.pid", "No such file or directory", 300), flush=True)
        time.sleep(2)
        print("down:", run("curl -sS -m 5 http://127.0.0.1:8080/index.html", "Connection refused", 180), flush=True)
        time.sleep(2.5)
        print("exit:", run("exit", "[LX] runpath rc=00000000"), flush=True)
        time.sleep(4)                      # finale: back at the ush prompt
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
