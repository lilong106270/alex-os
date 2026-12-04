#!/usr/bin/env python3
"""P3 closing demo: real screen recording of Alex OS in QEMU.
Boots from the ext2 root volume, unlocks, opens a real bash session
in the Terminal window and works the P3 corpus live: an offline dpkg
install, python3, git, sqlite3, curl against a host http.server,
and real gcc / Go / rustc compiles whose products run on camera.
A capture thread screendumps ~1 frame/s on a second monitor socket;
frames are encoded to results/demo-p3.mp4 targeting ~90 s (the
session itself runs much longer - playback is time-compressed,
every operation is real)."""
import os, shutil, socket, subprocess, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BASE = os.path.expanduser("~/workspace/.scratch-o61/demo-p3")
if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)
LOG = f"{BASE}/serial.log"
SOCK1 = f"{BASE}/mon1.sock"
SOCK2 = f"{BASE}/mon2.sock"
FRAMES = f"{BASE}/frames"
os.makedirs(FRAMES)
OUT = os.path.join(ROOT, "..", "..", "results", "demo-p3.mp4")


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


def main():
    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE   # maker staging must stay off the 512MB /tmp tmpfs (rootdir > 530MiB since o91)
    webdir = os.path.join(BASE, "web")
    os.makedirs(webdir)
    with open(os.path.join(webdir, "hello.txt"), "w") as fh:
        fh.write("CURL-DEMO-42\n")
    httpd = subprocess.Popen(["python3", "-m", "http.server", "8901",
                              "--directory", webdir, "--bind", "0.0.0.0"],
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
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
        "-device", "nvme,serial=LONGOSP3DEMO,id=nv0",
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
        # retype once on a miss instead of shipping a broken take.
        for _ in range(tries):
            m = len(serial())
            type_text(text + "\n")
            if wait_for(marker, timeout, m):
                return True
        return False

    def put(cmd, path, size, tries=4):
        # verify a typed source write by wc byte count: the count only
        # appears in wc's own output, never in the command echo, so a
        # dropped keystroke can no longer fake a pass. Retype until match.
        for _ in range(tries):
            m = len(serial())
            type_text(cmd + f" && wc -c {path}\n")
            if wait_for(f"{size} {path}", 180, m):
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
        type_text("export GOROOT=/usr/lib/go-1.22 GOCACHE=/tmp/gocache GOPATH=/tmp/gopath GOENV=off GOPROXY=off CGO_ENABLED=0\n")
        time.sleep(2)
        print("go-mod:", put("mkdir -p /tmp/gd1 && printf 'module gd1\\n\\ngo 1.22\\n' > /tmp/gd1/go.mod", "/tmp/gd1/go.mod", 20), flush=True)
        time.sleep(1.5)
        print("go-src:", put("printf 'package main\\nimport \"fmt\"\\nfunc main(){fmt.Println(\"GO-DEMO-42\")}\\n' > /tmp/gd1/main.go", "/tmp/gd1/main.go", 65), flush=True)
        time.sleep(1.5)
        print("go-ver:", run("cd /tmp/gd1 && /usr/lib/go-1.22/bin/go version", "go version go1.22", 600), flush=True)
        time.sleep(1.5)
        print("go:", run("cd /tmp/gd1 && /usr/lib/go-1.22/bin/go build -o /tmp/gd1/gd . > /tmp/gb.log 2>&1 && /tmp/gd1/gd", "GO-DEMO-42", 2700, tries=1), flush=True)
        time.sleep(2.5)
        print("rust-src:", put("printf 'fn main(){println!(\"RUST-DEMO-42\");}\\n' > /tmp/h.rs", "/tmp/h.rs", 37), flush=True)
        time.sleep(1.5)
        print("rustc:", run("rustc -O /tmp/h.rs -o /tmp/hr && /tmp/hr", "RUST-DEMO-42", 2700, tries=1), flush=True)
        time.sleep(3)
        print("gcc-src:", put("printf '#include <stdio.h>\\nint main(){printf(\"GCC-DEMO-42\\\\n\");return 0;}\\n' > /tmp/h.c", "/tmp/h.c", 65), flush=True)
        time.sleep(1.5)
        print("gcc:", run("gcc /tmp/h.c -o /tmp/h && /tmp/h", "GCC-DEMO-42", 900), flush=True)
        time.sleep(2.5)
        print("python:", run('python3 -c "print(\'PY-DEMO\', 6*7)"', "PY-DEMO 42"), flush=True)
        time.sleep(2.5)
        print("dpkg:", run("dpkg -i /pkgs/alex-hello_1.0_amd64.deb && cat /usr/share/alex-hello/hello.txt", "ALEX-DEB-HELLO-42", 300), flush=True)
        time.sleep(2.5)
        print("git:", run("git --version", "git version 2"), flush=True)
        time.sleep(2.5)
        print("sqlite:", run("sqlite3 :memory: \"create table t(a); insert into t values(42); select 'DB-DEMO', a from t;\"", "DB-DEMO|42"), flush=True)
        time.sleep(2.5)
        print("curl:", run("curl -s http://10.0.2.2:8901/hello.txt", "CURL-DEMO-42"), flush=True)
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
    httpd.terminate()
    n = nframes[0]
    print(f"frames: {n}", flush=True)
    fps = max(1.0, n / 90.0)
    subprocess.check_call(["ffmpeg", "-y", "-framerate", f"{fps:.3f}",
                           "-i", f"{FRAMES}/f%04d.ppm",
                           "-vf", "scale=2560:1440:flags=lanczos:force_original_aspect_ratio=decrease,pad=2560:1440:(ow-iw)/2:(oh-ih)/2,format=yuv420p",
                           "-c:v", "libx264", "-crf", "20",
                           OUT], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    print("wrote", OUT, os.path.getsize(OUT), flush=True)


if __name__ == "__main__":
    main()
