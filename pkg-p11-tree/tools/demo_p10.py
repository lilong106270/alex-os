#!/usr/bin/env python3
"""P10 closing demo: real screen recording of Alex OS in QEMU.
Boots the o153/o154 browser rig (virtio-gpu), unlocks, opens the
native browser and drives it through P10's flagship browser work:
cookie session (o154: /cookie-set 302 + Set-Cookie riding the
redirect to /cookie-echo) and a live form submission (o153:
form-get -> click [Go] -> /echo?q=hello result page).
A capture thread screendumps ~1 frame/s on the second monitor
socket; frames are encoded to results/demo-p10.mp4 at 2560x1440,
targeting ~75 s (the session runs longer - playback is
time-compressed, every operation is real)."""
import os, re, shutil, socket, subprocess, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BASE = os.path.expanduser("~/workspace/.scratch-o61/demo-p10")
if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)
LOG = f"{BASE}/serial.log"
SOCK1 = f"{BASE}/mon1.sock"
SOCK2 = f"{BASE}/mon2.sock"


class Mon:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        deadline = time.time() + 60      # socket can exist before QEMU listens
        while True:
            try:
                self.s.connect(path)
                break
            except OSError:
                if time.time() > deadline:
                    raise
                time.sleep(0.3)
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
        time.sleep(1.4)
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
    time.sleep(1.6)
    mon.cmd("mouse_button 0", 0.25)
    time.sleep(1.0)


def main():
    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{BASE}/boot.raw"], stdout=subprocess.DEVNULL)
    # Demo stages its data disk from the p10close harness's product:
    # its /CA.BND and probe set were verified there, and the full
    # make_ext2_root closure cannot be rebuilt in this environment
    # right now (host rustc driver libs were wiped by a VM swap).
    _prebuilt = os.path.expanduser(
        "~/workspace/.scratch-o61/p10close-state/nvme-data.raw")
    if os.path.exists(_prebuilt):
        shutil.copyfile(_prebuilt, f"{BASE}/ext2-data.raw")
    else:
        subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                               "--out", f"{BASE}/ext2-data.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{BASE}/vars.fd"])
    p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg",
        "-smp", "4", "-cpu", "max", "-m", "1024",
        "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
        "-drive", f"if=pflash,format=raw,file={BASE}/vars.fd",
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={BASE}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={BASE}/ext2-data.raw",
        "-device", "nvme,serial=LONGOSP10DEMO,id=nv0",   # no virtio-gpu here: the desktop draws on std VGA (GOP), which is what screendump captures - virtio-gpu scanout is not screendump-visible (o149 lesson)
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
        "-device", "virtio-net-pci,disable-legacy=on,netdev=n0",
        "-netdev", "user,id=n0",
        "-device", "ich9-usb-uhci1,id=uhci1",
        "-device", "usb-hub,bus=uhci1.0,port=1",
        "-device", "usb-kbd,bus=uhci1.0,port=1.1",
        "-device", "usb-mouse,bus=uhci1.0,port=1.2",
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

    server = subprocess.Popen(["python3", os.path.expanduser("~/workspace/.scratch-o61/o150-site/server.py")],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    checks = []

    def reqlog():
        try:
            return open(os.path.expanduser("~/workspace/.scratch-o61/o150-site/requests.log")).read()
        except OSError:
            return ""

    def nav(url, budget=40):
        m = len(serial())
        seat_click(mon, 300, 85)          # address bar
        time.sleep(0.5)
        type_text(url + "\n")
        ok = wait_for("[BROWSE] loaded bytes=", budget, m)
        time.sleep(4)
        return ok

    try:
        ok = wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 240)
        print("boot READY:", ok, flush=True)
        checks.append(ok)
        time.sleep(5)
        mon.click(640, 400)
        print("unlock:", wait_for("[WM] unlock", 30), flush=True)
        time.sleep(2.5)
        mon.click(400, 500)
        time.sleep(1.5)
        type_text("gui browser\n")
        print("browser open:", wait_for("[BROWSE] open", 30), flush=True)
        time.sleep(2)
        B = "http://10.0.2.2:18099"
        # Demo beat 1 (o154): cookie session - /cookie-set plants the
        # cookie via 302; /cookie-echo renders it back on screen.
        m = len(serial())
        print("D1 nav cookie-set:", nav(f"{B}/cookie-set"), flush=True)
        time.sleep(6)
        def _echoes():
            return [l for l in reqlog().splitlines() if l.startswith("COOKIE-ECHO")]
        ck = _echoes()
        print("D1 cookie-echo:", ck[-1] if ck else "none", flush=True)
        checks.append(bool(ck) and "present=True" in ck[-1])
        print("D2 nav cookie-echo:", nav(f"{B}/cookie-echo"), flush=True)
        time.sleep(6)
        ck = _echoes()
        print("D2 cookie-echo:", ck[-1] if ck else "none", flush=True)
        checks.append(bool(ck) and "present=True" in ck[-1])
        # Demo beat 2 / acceptance T1: form GET
        m = len(serial())
        print("T1 nav form-get:", nav(f"{B}/form-get.html"), flush=True)
        seat_click(mon, 200, 160)          # [Go] submit button (FORM diag: line 2)
        time.sleep(3)
        rl = reqlog()
        s = serial()[m:]
        get_hit = "GET /echo?q=hello" in rl
        submit_line = "[BROWSE] submit form=" in s and "GET" in s
        echo_page = "/echo?q=hello" in s
        print("T1 GET submit: server saw GET /echo?q=hello:", get_hit,
              "| submit line:", submit_line, "| echo page:", echo_page, flush=True)
        checks.append(get_hit and echo_page)
        # T2: form POST
        m = len(serial())
        print("T2 nav form-post:", nav(f"{B}/form-post.html"), flush=True)
        seat_click(mon, 200, 160)          # [Send] submit button (FORM diag: line 2)
        time.sleep(3)
        rl = reqlog()
        s = serial()[m:]
        post_hit = "POST /echo" in rl and "body=q=world" in rl
        if not post_hit:
            # The guest sometimes double-fires the submit click (seen in
            # serial: two [BROWSE] submit lines) and the second POST's
            # response can stall the page wait below; give the server
            # log a bounded grace period before scoring.
            for _ in range(40):
                rl = reqlog()
                if "POST /echo" in rl and "body=q=world" in rl:
                    post_hit = True
                    break
                time.sleep(0.5)
        submit_line = "[BROWSE] submit form=" in s and "POST" in s
        echo_page = "/echo" in s
        print("T2 POST submit: server saw POST /echo body=q=world:", post_hit,
              "| submit line:", submit_line, "| echo page:", echo_page, flush=True)
        checks.append(post_hit and echo_page)
        print(f"RESULT: {sum(checks)}/{len(checks)} PASS", flush=True)
    finally:
        _stop.set()
        _cap.join(timeout=5)
        n = _nf[0]
        print(f"frames: {n}", flush=True)
        if n:
            OUT = os.path.join(ROOT, "..", "..", "results", "demo-p10.mp4")
            fps = max(1.0, n / 75.0)
            subprocess.check_call(["ffmpeg", "-y", "-framerate", f"{fps:.3f}",
                "-i", f"{FRAMES}/f%04d.ppm",
                "-vf", "scale=2560:1440:flags=lanczos:force_original_aspect_ratio=decrease,pad=2560:1440:(ow-iw)/2:(oh-ih)/2,format=yuv420p",
                "-c:v", "libx264", "-crf", "20", OUT],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            print("wrote", OUT, os.path.getsize(OUT), flush=True)
        server.terminate()
        try:
            p.terminate()
        except Exception:
            pass
        time.sleep(1)
        try:
            p.kill()
        except Exception:
            pass


if __name__ == "__main__":
    main()
